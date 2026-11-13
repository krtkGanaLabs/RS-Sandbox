#include "RedSquirrelCompileDb.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace redsquirrel
{
	namespace
	{
		namespace fs = std::filesystem;
		using nlohmann::json;

		std::string Lower(std::string text)
		{
			std::transform(text.begin(), text.end(), text.begin(),
				[](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return text;
		}

		std::string Slashes(std::string text)
		{
			std::replace(text.begin(), text.end(), '\\', '/');
			return text;
		}

		bool HasDriveLetter(const std::string& text)
		{
			return (text.size() >= 2 && std::isalpha(static_cast<unsigned char>(text[0])) != 0 && text[1] == ':');
		}

		bool IsAbsolutePath(const std::string& path)
		{
			return (!path.empty() && (path[0] == '/' || HasDriveLetter(path)));
		}

		std::string NormalizePath(const std::string& path)
		{
			const std::string slashed = Slashes(path);
			if (slashed.empty())
			{
				return slashed;
			}
			return fs::path(slashed).lexically_normal().generic_string();
		}

		std::string JoinPath(const std::string& base, const std::string& relative)
		{
			if (base.empty() || IsAbsolutePath(relative))
			{
				return NormalizePath(relative);
			}
			return NormalizePath(Slashes(base) + "/" + Slashes(relative));
		}

		// "C:/x/CL.EXE" -> "cl"
		bool IsMsvcCompiler(const std::string& compiler)
		{
			std::string name = Lower(Slashes(compiler));
			const std::size_t slash = name.find_last_of('/');
			if (slash != std::string::npos)
			{
				name = name.substr(slash + 1);
			}
			if (name.size() > 4 && name.compare(name.size() - 4, 4, ".exe") == 0)
			{
				name.resize(name.size() - 4);
			}
			return (name == "cl" || name == "clang-cl");
		}

		bool ReadTextFile(const fs::path& path, std::string& text)
		{
			std::ifstream stream(path, std::ios::binary);
			if (!stream)
			{
				return false;
			}
			std::stringstream buffer;
			buffer << stream.rdbuf();
			text = buffer.str();
			return true;
		}

		bool ParseJsonFile(const fs::path& path, json& parsed, std::vector<std::string>& warnings)
		{
			std::string text;
			if (!ReadTextFile(path, text))
			{
				warnings.push_back("cannot read " + path.generic_string());
				return false;
			}
			parsed = json::parse(text, nullptr, false);
			if (parsed.is_discarded())
			{
				warnings.push_back("invalid JSON in " + path.generic_string());
				return false;
			}
			return true;
		}

		std::string StringOf(const json& object, const char* key)
		{
			if (object.is_object())
			{
				const auto found = object.find(key);
				if (found != object.end() && found->is_string())
				{
					return found->get<std::string>();
				}
			}
			return std::string();
		}

		FileCommand MakeCommand(const std::string& file, const std::string& directory, std::vector<std::string> arguments)
		{
			FileCommand command;
			command.file = file;
			command.directory = directory;
			command.arguments = std::move(arguments);
			if (!command.arguments.empty())
			{
				command.compiler = command.arguments.front();
			}
			command.msvcStyle = IsMsvcCompiler(command.compiler);
			return command;
		}
	}

	const FileCommand* CompileDb::Find(const std::string& absoluteFile) const
	{
		const std::string wanted = Lower(NormalizePath(absoluteFile));
		for (const FileCommand& command : commands)
		{
			if (Lower(command.file) == wanted)
			{
				return &command;
			}
		}
		return nullptr;
	}

	std::vector<std::string> SplitCommandLine(const std::string& command, bool windowsRules)
	{
		std::vector<std::string> result;
		const std::size_t length = command.size();
		std::size_t index = 0;

		if (windowsRules)
		{
			while (index < length)
			{
				while (index < length && std::isspace(static_cast<unsigned char>(command[index])) != 0)
				{
					++index;
				}
				if (index >= length)
				{
					break;
				}
				std::string token;
				bool inQuotes = false;
				while (index < length)
				{
					const char current = command[index];
					if (current == '\\')
					{
						std::size_t end = index;
						while (end < length && command[end] == '\\')
						{
							++end;
						}
						const std::size_t count = end - index;
						if (end < length && command[end] == '"')
						{
							token.append(count / 2, '\\');
							index = end;
							if (count % 2 == 1)
							{
								token += '"';
								++index;
							}
						}
						else
						{
							token.append(count, '\\');
							index = end;
						}
					}
					else if (current == '"')
					{
						if (inQuotes && index + 1 < length && command[index + 1] == '"')
						{
							token += '"';
							index += 2;
						}
						else
						{
							inQuotes = !inQuotes;
							++index;
						}
					}
					else if (!inQuotes && std::isspace(static_cast<unsigned char>(current)) != 0)
					{
						break;
					}
					else
					{
						token += current;
						++index;
					}
				}
				result.push_back(token);
			}
			return result;
		}

		std::string token;
		bool hasToken = false;
		while (index < length)
		{
			const char current = command[index];
			if (current == '\'')
			{
				hasToken = true;
				++index;
				while (index < length && command[index] != '\'')
				{
					token += command[index++];
				}
				++index;
			}
			else if (current == '"')
			{
				hasToken = true;
				++index;
				while (index < length && command[index] != '"')
				{
					if (command[index] == '\\' && index + 1 < length
						&& (command[index + 1] == '"' || command[index + 1] == '\\'
							|| command[index + 1] == '$' || command[index + 1] == '`'))
					{
						++index;
					}
					token += command[index++];
				}
				++index;
			}
			else if (current == '\\' && index + 1 < length)
			{
				hasToken = true;
				token += command[index + 1];
				index += 2;
			}
			else if (std::isspace(static_cast<unsigned char>(current)) != 0)
			{
				if (hasToken)
				{
					result.push_back(token);
					token.clear();
					hasToken = false;
				}
				++index;
			}
			else
			{
				hasToken = true;
				token += current;
				++index;
			}
		}
		if (hasToken)
		{
			result.push_back(token);
		}
		return result;
	}

	CompileDb ReadCompileCommands(const std::string& jsonText, const std::string& jsonPath)
	{
		CompileDb db;
		const json parsed = json::parse(jsonText, nullptr, false);
		if (parsed.is_discarded() || !parsed.is_array())
		{
			db.warnings.push_back("compile_commands.json is not a valid JSON array: " + jsonPath);
			return db;
		}

		for (const json& entry : parsed)
		{
			const std::string directory = NormalizePath(StringOf(entry, "directory"));
			const std::string fileText = StringOf(entry, "file");
			if (fileText.empty())
			{
				db.warnings.push_back("entry without file skipped");
				continue;
			}
			const std::string file = JoinPath(directory, fileText);

			std::vector<std::string> arguments;
			const auto argumentsIt = entry.find("arguments");
			if (argumentsIt != entry.end() && argumentsIt->is_array())
			{
				for (const json& argument : *argumentsIt)
				{
					if (argument.is_string())
					{
						arguments.push_back(argument.get<std::string>());
					}
				}
			}
			else
			{
				const std::string commandText = StringOf(entry, "command");
				if (commandText.empty())
				{
					db.warnings.push_back("entry without command or arguments skipped: " + file);
					continue;
				}
				arguments = SplitCommandLine(commandText, true);
				const bool windows = (!arguments.empty()
					&& (IsMsvcCompiler(arguments.front()) || HasDriveLetter(arguments.front())))
					|| HasDriveLetter(directory) || HasDriveLetter(fileText);
				if (!windows)
				{
					arguments = SplitCommandLine(commandText, false);
				}
			}
			if (arguments.empty())
			{
				db.warnings.push_back("entry with empty command skipped: " + file);
				continue;
			}
			db.commands.push_back(MakeCommand(file, directory, std::move(arguments)));
		}

		if (!db.commands.empty())
		{
			db.source = "compile_commands.json";
			db.location = jsonPath;
		}
		return db;
	}

	CompileDb ReadCMakeFileApi(const std::string& buildDir)
	{
		CompileDb db;
		const fs::path replyDir = fs::path(buildDir) / ".cmake" / "api" / "v1" / "reply";
		std::error_code error;
		if (!fs::is_directory(replyDir, error))
		{
			db.warnings.push_back("no CMake File API reply in " + buildDir);
			return db;
		}

		// Newest index = last name (names carry a timestamp).
		std::string newestIndex;
		for (const fs::directory_entry& item : fs::directory_iterator(replyDir, error))
		{
			const std::string name = item.path().filename().string();
			if (name.rfind("index-", 0) == 0 && item.path().extension() == ".json" && name > newestIndex)
			{
				newestIndex = name;
			}
		}
		if (newestIndex.empty())
		{
			db.warnings.push_back("no index-*.json in " + replyDir.generic_string());
			return db;
		}

		json index;
		if (!ParseJsonFile(replyDir / newestIndex, index, db.warnings))
		{
			return db;
		}

		std::string codemodelFile;
		std::string toolchainsFile;
		const auto objects = index.find("objects");
		if (objects != index.end() && objects->is_array())
		{
			for (const json& object : *objects)
			{
				const std::string kind = StringOf(object, "kind");
				if (kind == "codemodel")
				{
					codemodelFile = StringOf(object, "jsonFile");
				}
				else if (kind == "toolchains")
				{
					toolchainsFile = StringOf(object, "jsonFile");
				}
			}
		}
		if (codemodelFile.empty())
		{
			db.warnings.push_back("CMake File API index has no codemodel reply");
			return db;
		}

		json codemodel;
		if (!ParseJsonFile(replyDir / codemodelFile, codemodel, db.warnings))
		{
			return db;
		}
		const std::string sourceDir = Slashes(codemodel.value("paths", json::object()).value("source", std::string()));
		const std::string codemodelBuildDir = Slashes(codemodel.value("paths", json::object()).value("build", buildDir));

		// language -> compiler path
		std::map<std::string, std::string> compilers;
		if (!toolchainsFile.empty())
		{
			json toolchains;
			if (ParseJsonFile(replyDir / toolchainsFile, toolchains, db.warnings))
			{
				const auto list = toolchains.find("toolchains");
				if (list != toolchains.end() && list->is_array())
				{
					for (const json& toolchain : *list)
					{
						const std::string path = StringOf(toolchain.value("compiler", json::object()), "path");
						if (!path.empty())
						{
							compilers[StringOf(toolchain, "language")] = Slashes(path);
						}
					}
				}
			}
		}

		const auto configurations = codemodel.find("configurations");
		if (configurations == codemodel.end() || !configurations->is_array() || configurations->empty())
		{
			db.warnings.push_back("CMake File API codemodel has no configurations");
			return db;
		}

		const bool windowsTree = HasDriveLetter(sourceDir);
		for (const json& targetRef : (*configurations)[0].value("targets", json::array()))
		{
			const std::string targetFile = StringOf(targetRef, "jsonFile");
			json target;
			if (targetFile.empty() || !ParseJsonFile(replyDir / targetFile, target, db.warnings))
			{
				continue;
			}
			const json groups = target.value("compileGroups", json::array());
			for (const json& source : target.value("sources", json::array()))
			{
				const auto groupIndexIt = source.find("compileGroupIndex");
				const std::string sourcePath = StringOf(source, "path");
				if (groupIndexIt == source.end() || !groupIndexIt->is_number_integer() || sourcePath.empty())
				{
					continue;
				}
				const long groupIndex = groupIndexIt->get<long>();
				if (groupIndex < 0 || static_cast<std::size_t>(groupIndex) >= groups.size())
				{
					continue;
				}
				const json& group = groups[static_cast<std::size_t>(groupIndex)];

				const std::string language = StringOf(group, "language");
				std::string compiler;
				const auto compilerIt = compilers.find(language);
				if (compilerIt != compilers.end())
				{
					compiler = compilerIt->second;
				}
				std::vector<std::string> fragments;
				for (const json& fragment : group.value("compileCommandFragments", json::array()))
				{
					const std::vector<std::string> parts = SplitCommandLine(StringOf(fragment, "fragment"), windowsTree);
					fragments.insert(fragments.end(), parts.begin(), parts.end());
				}
				if (compiler.empty())
				{
					const bool slashFlags = !fragments.empty() && fragments.front().size() > 1 && fragments.front()[0] == '/';
					compiler = (windowsTree || slashFlags) ? "cl.exe" : "c++";
				}
				const bool msvc = IsMsvcCompiler(compiler);

				std::vector<std::string> arguments;
				arguments.push_back(compiler);
				arguments.insert(arguments.end(), fragments.begin(), fragments.end());
				const std::string sysroot = StringOf(group.value("sysroot", json::object()), "path");
				if (!sysroot.empty() && !msvc)
				{
					arguments.push_back("--sysroot=" + sysroot);
				}
				for (const json& include : group.value("includes", json::array()))
				{
					const std::string path = StringOf(include, "path");
					if (!path.empty())
					{
						arguments.push_back((msvc ? "/I" : "-I") + path);
					}
				}
				for (const json& define : group.value("defines", json::array()))
				{
					const std::string text = StringOf(define, "define");
					if (!text.empty())
					{
						arguments.push_back((msvc ? "/D" : "-D") + text);
					}
				}
				const std::string file = JoinPath(sourceDir, sourcePath);
				arguments.push_back(file);
				db.commands.push_back(MakeCommand(file, NormalizePath(codemodelBuildDir), std::move(arguments)));
			}
		}

		if (!db.commands.empty())
		{
			db.source = "CMake File API";
			db.location = buildDir;
		}
		else
		{
			db.warnings.push_back("CMake File API reply has no compiled sources in " + buildDir);
		}
		return db;
	}

	std::vector<std::string> CompileDbCandidates(const std::string& repoRoot)
	{
		std::vector<std::string> result;
		std::error_code error;
		const fs::path root(repoRoot);
		if (!fs::is_directory(root, error))
		{
			return result;
		}
		result.push_back(root.generic_string());
		if (fs::is_directory(root / "build", error))
		{
			result.push_back((root / "build").generic_string());
		}

		std::vector<std::string> presets;
		const fs::path presetRoot = root / "out" / "build";
		if (fs::is_directory(presetRoot, error))
		{
			for (const fs::directory_entry& item : fs::directory_iterator(presetRoot, error))
			{
				if (item.is_directory(error))
				{
					presets.push_back(item.path().generic_string());
				}
			}
		}
		std::vector<std::string> clionFolders;
		for (const fs::directory_entry& item : fs::directory_iterator(root, error))
		{
			if (item.is_directory(error) && item.path().filename().string().rfind("cmake-build-", 0) == 0)
			{
				clionFolders.push_back(item.path().generic_string());
			}
		}
		std::sort(presets.begin(), presets.end());
		std::sort(clionFolders.begin(), clionFolders.end());
		result.insert(result.end(), presets.begin(), presets.end());
		result.insert(result.end(), clionFolders.begin(), clionFolders.end());
		return result;
	}

	std::string LocalCompileDbFolder(const std::string& dataFolder, const std::string& repoId)
	{
		return (fs::path(dataFolder) / "compiledb" / repoId).generic_string();
	}

	CompileDb FindCompileDb(const std::string& repoRoot, const std::vector<std::string>& extraFolders)
	{
		std::vector<std::string> folders = extraFolders;
		for (const std::string& candidate : CompileDbCandidates(repoRoot))
		{
			if (std::find(folders.begin(), folders.end(), candidate) == folders.end())
			{
				folders.push_back(candidate);
			}
		}

		std::vector<std::string> warnings;
		for (const std::string& folder : folders)
		{
			std::error_code error;
			const fs::path jsonPath = fs::path(folder) / "compile_commands.json";
			std::string text;
			if (fs::is_regular_file(jsonPath, error) && ReadTextFile(jsonPath, text))
			{
				CompileDb db = ReadCompileCommands(text, jsonPath.generic_string());
				if (!db.commands.empty())
				{
					return db;
				}
				warnings.insert(warnings.end(), db.warnings.begin(), db.warnings.end());
			}
			if (fs::is_directory(fs::path(folder) / ".cmake" / "api" / "v1" / "reply", error))
			{
				CompileDb db = ReadCMakeFileApi(folder);
				if (!db.commands.empty())
				{
					return db;
				}
				warnings.insert(warnings.end(), db.warnings.begin(), db.warnings.end());
			}
		}

		CompileDb empty;
		empty.warnings = warnings;
		std::string looked;
		for (const std::string& folder : folders)
		{
			looked += (looked.empty() ? "" : ", ") + folder;
		}
		empty.warnings.push_back("no compile database found; looked in: " + (looked.empty() ? std::string("(nowhere)") : looked));
		return empty;
	}
}
