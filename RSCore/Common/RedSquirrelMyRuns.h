#pragma once

// "My runs" of the Log tab: cards the person defines, each a name and one of four things to run again with one click: a test filter
// (a gtest filter run through Bench), a click script (by name, run through Bench), a chain (a library preset) or Run APACE (the program
// set in Settings > Run APACE). The definitions live in the user data folder (myruns.json) and never leave this PC. A card is offered only
// when this build and the settings allow it: MyRunBlockedReason says why not, and the page greys the Run button with that reason.

#include <filesystem>
#include <string>
#include <vector>

#include "nlohmann/json.hpp"

namespace redsquirrel
{
	enum class MyRunKind { TestFilter, ClickScript, Chain, RunApace };

	struct MyRunCard
	{
		std::string id;       // "run-1", "run-2" ...
		std::string name;     // what the person calls it
		MyRunKind kind = MyRunKind::TestFilter;
		std::string target;   // the gtest filter, the script name, the preset id; empty for Run APACE (the program is the setting's)
	};

	const char* MyRunKindName(MyRunKind kind);       // test_filter, click_script, chain, run_apace
	const char* MyRunKindLabel(MyRunKind kind);      // Test filter, Click script, Chain, Run APACE
	bool MyRunKindFromName(const std::string& name, MyRunKind& kind);

	// "" when the card can be saved, else why not: a name (1 to 60 characters, no line ends), and a target that fits the kind
	// (a filter of test-name characters, a script name of letters, digits, _ and -, a preset id; none for Run APACE).
	std::string ValidateMyRun(const MyRunCard& card);

	// What decides whether a card is offered; the page fills it from the open repository, the build and the settings.
	struct MyRunContext
	{
		bool repositoryOpen = false;
		bool buildPresent = false;                 // Bench has a build folder or a build command: something to test
		bool scriptsAllowed = false;               // Settings > Run APACE > Allow scripts
		std::vector<std::string> scriptNames;      // the click scripts of tests/ui/suite.json; empty: the list is not known (any name is accepted)
		bool chainsAvailable = true;               // the chain editor is in this build
		std::string apaceProgram;                  // Settings > Run APACE
	};
	// "" when the card can run now, else the short reason for the tooltip.
	std::string MyRunBlockedReason(const MyRunCard& card, const MyRunContext& context);

	nlohmann::json MyRunsToJson(const std::vector<MyRunCard>& cards);
	std::vector<MyRunCard> MyRunsFromJson(const nlohmann::json& document);
	// <user data folder>/myruns.json. Read and written off the UI thread; the write is not entered in the action log (it is the log's own page).
	std::filesystem::path MyRunsFile(const std::filesystem::path& userDataFolder);
	std::vector<MyRunCard> LoadMyRuns(const std::filesystem::path& userDataFolder);
	bool SaveMyRuns(const std::filesystem::path& userDataFolder, const std::vector<MyRunCard>& cards, std::string& error);
	// The next free "run-<n>".
	std::string NewMyRunId(const std::vector<MyRunCard>& cards);
}
