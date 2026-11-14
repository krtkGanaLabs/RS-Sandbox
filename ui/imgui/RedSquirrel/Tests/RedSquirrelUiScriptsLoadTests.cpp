#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelUiScript.h"

using namespace redsquirrel;

#ifndef REDSQUIRREL_UI_SCRIPTS_DIR
#error "REDSQUIRREL_UI_SCRIPTS_DIR must name the tests/ui folder"
#endif

namespace
{
	// Every script of tests/ui, by file name.
	std::vector<std::filesystem::path> RedSquirrelUiScriptFiles()
	{
		std::vector<std::filesystem::path> files;
		for (const auto& entry : std::filesystem::directory_iterator(REDSQUIRREL_UI_SCRIPTS_DIR))
			if (entry.is_regular_file() && entry.path().extension() == ".rsui")
				files.push_back(entry.path());
		std::sort(files.begin(), files.end());
		return files;
	}
}

// A script with a line the player cannot parse only fails when somebody runs it; this finds it with the unit tests.
TEST(RedSquirrelUiScripts, EveryScriptOfTestsUiLoads)
{
	const std::vector<std::filesystem::path> files = RedSquirrelUiScriptFiles();
	ASSERT_FALSE(files.empty()) << "no .rsui scripts in " << REDSQUIRREL_UI_SCRIPTS_DIR;
	std::vector<std::string> failures;
	for (const std::filesystem::path& file : files)
	{
		RedSquirrelUiScript script;
		std::string error;
		if (!script.Load(file, error))
			failures.push_back(error);   // "<file>:<line>: <problem>"
	}
	for (const std::string& failure : failures)
		ADD_FAILURE() << failure;
}
