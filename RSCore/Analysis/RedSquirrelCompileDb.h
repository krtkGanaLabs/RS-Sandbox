#pragma once

#include <string>
#include <vector>

namespace redsquirrel
{
	// One translation unit and the command that builds it.
	struct FileCommand
	{
		std::string file;                    // absolute, '/' separators
		std::string directory;               // working directory of the command
		std::vector<std::string> arguments;  // argv, compiler at [0]
		std::string compiler;                // arguments[0]
		bool msvcStyle = false;              // cl.exe or clang-cl
	};

	struct CompileDb
	{
		std::string source;  // "compile_commands.json" | "CMake File API" | ""
		std::string location;
		std::vector<FileCommand> commands;
		std::vector<std::string> warnings;

		// Case-insensitive; accepts '/' or '\\'. Returns nullptr when unknown.
		const FileCommand* Find(const std::string& absoluteFile) const;
	};

	// windowsRules: CommandLineToArgvW rules, otherwise shell-like POSIX rules.
	std::vector<std::string> SplitCommandLine(const std::string& command, bool windowsRules);

	CompileDb ReadCompileCommands(const std::string& jsonText, const std::string& jsonPath);
	CompileDb ReadCMakeFileApi(const std::string& buildDir);

	// Existing build folders to look in: root, root/build, root/out/build/*, root/cmake-build-*.
	std::vector<std::string> CompileDbCandidates(const std::string& repoRoot);
	std::string LocalCompileDbFolder(const std::string& dataFolder, const std::string& repoId);

	// extraFolders are tried first, then CompileDbCandidates(repoRoot).
	CompileDb FindCompileDb(const std::string& repoRoot, const std::vector<std::string>& extraFolders);
}
