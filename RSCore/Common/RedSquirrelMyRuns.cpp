#include "RedSquirrelMyRuns.h"

#include <algorithm>
#include <fstream>
#include <sstream>

#include "RedSquirrelActionLog.h"
#include "RedSquirrelApaceRunner.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelThreads.h"
#include "RedSquirrelUserData.h"

namespace redsquirrel
{
	namespace
	{
		bool AllOf(const std::string& text, const char* allowed)
		{
			return (!text.empty() && text.find_first_not_of(allowed) == std::string::npos);
		}

		constexpr const char* kFilterCharacters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.*:?-/";
		constexpr const char* kScriptCharacters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
		constexpr const char* kPresetCharacters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_.-/ ";
	}

	const char* MyRunKindName(MyRunKind kind)
	{
		switch (kind)
		{
		case MyRunKind::TestFilter: return "test_filter";
		case MyRunKind::ClickScript: return "click_script";
		case MyRunKind::Chain: return "chain";
		case MyRunKind::RunApace: return "run_apace";
		}
		return "test_filter";
	}

	const char* MyRunKindLabel(MyRunKind kind)
	{
		switch (kind)
		{
		case MyRunKind::TestFilter: return "Test filter";
		case MyRunKind::ClickScript: return "Click script";
		case MyRunKind::Chain: return "Playbook";
		case MyRunKind::RunApace: return "Run APACE";
		}
		return "Test filter";
	}

	bool MyRunKindFromName(const std::string& name, MyRunKind& kind)
	{
		for (const MyRunKind candidate : { MyRunKind::TestFilter, MyRunKind::ClickScript, MyRunKind::Chain, MyRunKind::RunApace })
			if (name == MyRunKindName(candidate))
			{
				kind = candidate;
				return true;
			}
		return false;
	}

	std::string ValidateMyRun(const MyRunCard& card)
	{
		if (card.name.empty() || card.name.size() > 60 || card.name.find_first_of("\r\n") != std::string::npos)
			return "Give the card a name of 1 to 60 characters.";
		switch (card.kind)
		{
		case MyRunKind::TestFilter:
			return (AllOf(card.target, kFilterCharacters) ? std::string() : std::string("A test filter is test names with * and : between them, like Axis.*:Watcher.Full*."));
		case MyRunKind::ClickScript:
			return (AllOf(card.target, kScriptCharacters) ? std::string() : std::string("A click script is its name without .rsui, like smoke."));
		case MyRunKind::Chain:
			return (AllOf(card.target, kPresetCharacters) ? std::string() : std::string("A playbook is the id of a preset in the library."));
		case MyRunKind::RunApace:
			return (card.target.empty() ? std::string() : std::string("Run APACE uses the program set in Settings > Run APACE: leave the target empty."));
		}
		return {};
	}

	std::string MyRunBlockedReason(const MyRunCard& card, const MyRunContext& context)
	{
		switch (card.kind)
		{
		case MyRunKind::TestFilter:
			if (!context.repositoryOpen)
				return "Open a repository first: tests run on a repository's build.";
			if (!context.buildPresent)
				return "Nothing is built to test: set a build command in Bench settings.";
			return {};
		case MyRunKind::ClickScript:
			if (!context.repositoryOpen)
				return "Open a repository first: click scripts run in the app built from it.";
			if (!context.buildPresent)
				return "Nothing is built to run the script in: set a build command in Bench settings.";
			if (!context.scriptNames.empty() && std::find(context.scriptNames.begin(), context.scriptNames.end(), card.target) == context.scriptNames.end())
				return ("This build has no click script called " + card.target + ".");
			return {};
		case MyRunKind::Chain:
			return (context.chainsAvailable ? std::string() : std::string("Playbooks are not in this build."));
		case MyRunKind::RunApace:
		{
			if (context.apaceProgram.empty())
				return "Set the APACE program in Settings > Run APACE first.";
			const std::string problem = ApaceRunner::Check(context.apaceProgram);
			if (!problem.empty())
				return problem;
			if (!context.scriptsAllowed && IsScriptProgram(context.apaceProgram))
				return "Scripts are off (Settings > Run APACE > Allow scripts).";
			return {};
		}
		}
		return {};
	}

	nlohmann::json MyRunsToJson(const std::vector<MyRunCard>& cards)
	{
		nlohmann::json list = nlohmann::json::array();
		for (const MyRunCard& card : cards)
			list.push_back({ { "id", card.id }, { "name", card.name }, { "kind", MyRunKindName(card.kind) }, { "target", card.target } });
		return { { "version", 1 }, { "runs", list } };
	}

	std::vector<MyRunCard> MyRunsFromJson(const nlohmann::json& document)
	{
		std::vector<MyRunCard> cards;
		if (!document.is_object() || !document.contains("runs") || !document["runs"].is_array())
			return cards;
		for (const nlohmann::json& item : document["runs"])
		{
			if (!item.is_object())
				continue;
			MyRunCard card;
			card.id = item.value("id", std::string());
			card.name = item.value("name", std::string());
			card.target = item.value("target", std::string());
			if (card.id.empty() || !MyRunKindFromName(item.value("kind", std::string()), card.kind) || !ValidateMyRun(card).empty())
				continue;   // a hand-edited card that does not fit is left out, never run
			cards.push_back(std::move(card));
		}
		return cards;
	}

	std::filesystem::path MyRunsFile(const std::filesystem::path& userDataFolder)
	{
		return (userDataFolder / "myruns.json");
	}

	std::vector<MyRunCard> LoadMyRuns(const std::filesystem::path& userDataFolder)
	{
		AssertNotUiThread("file");
		std::ifstream stream(MyRunsFile(userDataFolder), std::ios::binary);
		if (!stream)
			return {};
		std::ostringstream text;
		text << stream.rdbuf();
		return MyRunsFromJson(nlohmann::json::parse(text.str(), nullptr, false));
	}

	bool SaveMyRuns(const std::filesystem::path& userDataFolder, const std::vector<MyRunCard>& cards, std::string& error)
	{
		const ActionSuppressScope own;   // the cards are the log page's own data, not an action to list
		return WriteFileAtomic(MyRunsFile(userDataFolder), MyRunsToJson(cards).dump(1, '\t') + "\n", error, true);
	}

	std::string NewMyRunId(const std::vector<MyRunCard>& cards)
	{
		for (int number = 1;; ++number)
		{
			const std::string id = "run-" + std::to_string(number);
			if (std::none_of(cards.begin(), cards.end(), [&id](const MyRunCard& card) { return card.id == id; }))
				return id;
		}
	}
}
