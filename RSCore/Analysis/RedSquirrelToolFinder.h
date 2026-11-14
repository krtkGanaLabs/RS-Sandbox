#pragma once

#include <atomic>
#include <map>
#include <string>
#include <vector>

namespace redsquirrel
{
	// One Visual Studio installation as vswhere reports it.
	struct VsInstall
	{
		std::string path;
		std::string version;
		std::string displayName;
	};

	// One analysis tool: where it is and what it says its version is.
	struct ToolInfo
	{
		std::string id;        // msvc | clang-tidy | cmake | ninja | cppcheck
		bool found = false;
		std::string path;
		std::string version;
		std::string why;       // when not found: one sentence on how to get it
		std::string vcvars;    // msvc only: vcvars64.bat
	};

	struct ToolPaths
	{
		std::string vsInstall;
		std::string msvcVersionFolder;
	};

	// Pure parsing (no process, no disk).
	// vswhere -format json output, newest version first; bad JSON gives an empty list.
	std::vector<VsInstall> ParseVswhere(const std::string& jsonText);
	// The highest "14.44.35207"-style name, compared number by number; empty when there is none.
	std::string LatestMsvcToolsVersion(const std::vector<std::string>& folderNames);

	std::string MsvcClPath(const ToolPaths& paths);
	std::string ClangTidyPathInVs(const std::string& vsInstall);
	std::string CMakePathInVs(const std::string& vsInstall);
	std::string NinjaPathInVs(const std::string& vsInstall);
	std::string VcvarsPath(const std::string& vsInstall);

	std::string ParseClVersion(const std::string& text);
	std::string ParseClangTidyVersion(const std::string& text);
	std::string ParseCMakeVersion(const std::string& text);
	std::string ParseCppcheckVersion(const std::string& text);

	// NAME=value lines of the `set` command (CRLF ok); the first '=' splits.
	std::map<std::string, std::string> ParseSetOutput(const std::string& text);
	// Names whose value is new or different in after (INCLUDE, LIB, PATH ...), sorted.
	std::vector<std::string> EnvironmentDifference(const std::map<std::string, std::string>& before,
		const std::map<std::string, std::string>& after);

	// Looks for msvc, clang-tidy, cmake, ninja and cppcheck, in that order. overrides: id -> path from settings.
	// Never throws; a tool that is not found carries a `why`.
	std::vector<ToolInfo> FindAnalysisTools(const std::map<std::string, std::string>& overrides, const std::atomic<bool>* cancel = nullptr);
}
