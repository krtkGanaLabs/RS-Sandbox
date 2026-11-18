#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "RedSquirrelActionLog.h"
#include "RedSquirrelMyRuns.h"
#include "RedSquirrelThreads.h"

using namespace redsquirrel;

namespace
{
	MyRunCard Card(const std::string& id, const std::string& name, MyRunKind kind, const std::string& target)
	{
		MyRunCard card;
		card.id = id;
		card.name = name;
		card.kind = kind;
		card.target = target;
		return card;
	}

	MyRunContext Ready()
	{
		MyRunContext context;
		context.repositoryOpen = true;
		context.buildPresent = true;
		context.scriptsAllowed = false;
		context.scriptNames = { "smoke", "git", "data", "runapace" };
		return context;
	}
}

TEST(MyRuns, ACardNeedsANameAndATargetThatFitsItsKind)
{
	EXPECT_TRUE(ValidateMyRun(Card("run-1", "Axis tests", MyRunKind::TestFilter, "Axis.*:Watcher.Full*")).empty());
	EXPECT_FALSE(ValidateMyRun(Card("run-1", "", MyRunKind::TestFilter, "Axis.*")).empty());
	EXPECT_FALSE(ValidateMyRun(Card("run-1", std::string(61, 'x'), MyRunKind::TestFilter, "Axis.*")).empty());
	EXPECT_FALSE(ValidateMyRun(Card("run-1", "two\nlines", MyRunKind::TestFilter, "Axis.*")).empty());
	EXPECT_FALSE(ValidateMyRun(Card("run-1", "a", MyRunKind::TestFilter, "Axis.* && del *")).empty()) << "no shell characters in a filter";
	EXPECT_FALSE(ValidateMyRun(Card("run-1", "a", MyRunKind::TestFilter, "")).empty());
	EXPECT_TRUE(ValidateMyRun(Card("run-1", "a", MyRunKind::ClickScript, "smoke")).empty());
	EXPECT_FALSE(ValidateMyRun(Card("run-1", "a", MyRunKind::ClickScript, "..\\evil")).empty());
	EXPECT_TRUE(ValidateMyRun(Card("run-1", "a", MyRunKind::Chain, "pr.review")).empty());
	EXPECT_TRUE(ValidateMyRun(Card("run-1", "a", MyRunKind::RunApace, "")).empty());
	EXPECT_FALSE(ValidateMyRun(Card("run-1", "a", MyRunKind::RunApace, "C:/apace.exe")).empty()) << "the program is the setting's, never the card's";
}

TEST(MyRuns, OnlyWhatTheBuildAndTheSettingsAllowIsOffered)
{
	MyRunContext context = Ready();
	EXPECT_TRUE(MyRunBlockedReason(Card("r", "a", MyRunKind::TestFilter, "Axis.*"), context).empty());
	EXPECT_TRUE(MyRunBlockedReason(Card("r", "a", MyRunKind::ClickScript, "smoke"), context).empty());
	EXPECT_NE(MyRunBlockedReason(Card("r", "a", MyRunKind::ClickScript, "nothere"), context).find("no click script"), std::string::npos);

	context.buildPresent = false;
	EXPECT_NE(MyRunBlockedReason(Card("r", "a", MyRunKind::TestFilter, "Axis.*"), context).find("Nothing is built"), std::string::npos);
	EXPECT_NE(MyRunBlockedReason(Card("r", "a", MyRunKind::ClickScript, "smoke"), context).find("Nothing is built"), std::string::npos);
	context.repositoryOpen = false;
	EXPECT_NE(MyRunBlockedReason(Card("r", "a", MyRunKind::TestFilter, "Axis.*"), context).find("Open a repository"), std::string::npos);

	context = Ready();
	EXPECT_NE(MyRunBlockedReason(Card("r", "a", MyRunKind::RunApace, ""), context).find("Set the APACE program"), std::string::npos);
	context.apaceProgram = "relative.exe";
	EXPECT_FALSE(MyRunBlockedReason(Card("r", "a", MyRunKind::RunApace, ""), context).empty()) << "ApaceRunner::Check refuses what is not a full .exe path";
	context.apaceProgram = "C:/Windows/System32/powershell.exe";
	EXPECT_FALSE(MyRunBlockedReason(Card("r", "a", MyRunKind::RunApace, ""), context).empty()) << "a script interpreter is never the APACE program";

	context = Ready();
	context.chainsAvailable = false;
	EXPECT_NE(MyRunBlockedReason(Card("r", "a", MyRunKind::Chain, "pr.review"), context).find("not in this build"), std::string::npos);
}

TEST(MyRuns, CardsRoundTripThroughJsonAndAHandEditedBadCardIsDropped)
{
	const std::vector<MyRunCard> cards = { Card("run-1", "Axis", MyRunKind::TestFilter, "Axis.*"), Card("run-2", "APACE", MyRunKind::RunApace, "") };
	const std::vector<MyRunCard> back = MyRunsFromJson(MyRunsToJson(cards));
	ASSERT_EQ(back.size(), 2u);
	EXPECT_EQ(back[0].name, "Axis");
	EXPECT_EQ(back[0].kind, MyRunKind::TestFilter);
	EXPECT_EQ(back[1].kind, MyRunKind::RunApace);

	nlohmann::json edited = MyRunsToJson(cards);
	edited["runs"].push_back({ { "id", "run-3" }, { "name", "bad" }, { "kind", "click_script" }, { "target", "x && del *" } });
	edited["runs"].push_back({ { "id", "run-4" }, { "name", "unknown" }, { "kind", "format_disk" }, { "target", "" } });
	edited["runs"].push_back("not an object");
	EXPECT_EQ(MyRunsFromJson(edited).size(), 2u);
	EXPECT_TRUE(MyRunsFromJson(nlohmann::json::parse("[]", nullptr, false)).empty());
	EXPECT_EQ(NewMyRunId(cards), "run-3");
	EXPECT_EQ(NewMyRunId({}), "run-1");
}

TEST(MyRuns, TheFileLivesInTheUserDataFolderAndSavingIsNotAnActionLogEntry)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_myruns_file";
	std::filesystem::remove_all(folder);
	ActionLogShutdown();
	ActionLogClearMemory();
	std::string error;
	ASSERT_TRUE(SaveMyRuns(folder, { Card("run-1", "Axis", MyRunKind::TestFilter, "Axis.*") }, error)) << error;
	EXPECT_TRUE(std::filesystem::exists(folder / "myruns.json"));
	EXPECT_TRUE(ActionLogRecent().empty());
	const std::vector<MyRunCard> loaded = LoadMyRuns(folder);
	ASSERT_EQ(loaded.size(), 1u);
	EXPECT_EQ(loaded[0].target, "Axis.*");
	EXPECT_TRUE(LoadMyRuns(folder / "nowhere").empty());
	std::filesystem::remove_all(folder);
}
