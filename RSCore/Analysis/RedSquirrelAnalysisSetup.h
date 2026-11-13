#pragma once
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelAnalysisProviders.h"
#include "RedSquirrelCompileDb.h"
#include "RedSquirrelToolFinder.h"

namespace redsquirrel
{
	class AppConfigStore;

	// What the Tools card on Tests › Static chose, kept in the settings (keys analysis_tools_on, analysis_level_<id>,
	// analysis_path_<id>): which analysers run, how strict each is, and a path the person set when one was not found.
	struct AnalysisChoices
	{
		std::map<std::string, bool> enabled;            // "msvc" | "clang-tidy" | "cppcheck"; missing: on when found
		std::map<std::string, AnalysisLevel> levels;    // missing: Recommended
		std::map<std::string, std::string> overrides;   // id -> path
	};
	AnalysisChoices ReadAnalysisChoices(AppConfigStore& config);
	void WriteAnalysisChoices(AppConfigStore& config, const AnalysisChoices& choices);
	bool AnalyserOn(const AnalysisChoices& choices, const std::string& id, bool found);
	AnalysisLevel AnalyserLevel(const AnalysisChoices& choices, const std::string& id);

	// When the repository has no compile database: one command per source file guessed from the tree (the C++ standard
	// from CMakeLists/vcxproj when it says one, else C++20; every folder that holds headers as an include path; no defines).
	// Less exact than the real flags (a define-dependent branch may be missed), so findings carry the chip "guessed flags".
	// msvcStyle: cl.exe arguments (/std:c++20 /EHsc /I...), else c++ (-std=c++20 -I...).
	CompileDb GuessCompileDb(const std::string& root, const std::vector<std::string>& relativeFiles, bool msvcStyle,
		const std::string& compiler);

	// "Prepare compile database": a configure-only CMake run with VS's own cmake and ninja (no build), MSVC as the compiler,
	// into outFolder, which then holds compile_commands.json. Needs a CMakeLists.txt at root. Blocking; run it in a task.
	struct PrepareResult
	{
		bool ok = false;
		std::string folder;      // outFolder when ok
		std::string message;     // the last lines of cmake's output when it failed, or "Ready: N files"
		double seconds = 0.0;
	};
	std::vector<std::string> PrepareCompileDbArguments(const std::string& root, const std::string& outFolder, const ToolInfo& ninja,
		bool useMsvc);   // the cmake arguments, pure, for tests
	PrepareResult PrepareCompileDb(const std::string& root, const std::string& outFolder, const ToolInfo& cmake, const ToolInfo& ninja,
		const ToolInfo* msvc, const ProcessEnvironment& msvcEnvironment);
}
