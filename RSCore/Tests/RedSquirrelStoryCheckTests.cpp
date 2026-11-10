#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <set>

#include "RSCore.h"
#include "RedSquirrelAdoDemo.h"
#include "RedSquirrelAdoStore.h"
#include "RedSquirrelMeaningSearch.h"
#include "RedSquirrelPaths.h"
#include "RedSquirrelProcess.h"
#include "RedSquirrelStoryCheck.h"
#include "RedSquirrelStoryCommands.h"

using namespace redsquirrel;

namespace
{
	// Story 1175 of the demo copy: acceptance bullets plus an "Included" scope with code names.
	ado::WorkItem ValveStory()
	{
		const ado::AdoSnapshot snapshot = ado::DemoSnapshot();
		const ado::WorkItem* story = snapshot.FindWorkItem(1175);
		return story != nullptr ? *story : ado::WorkItem{};
	}

	ChangeSet ValveChange(bool withTest)
	{
		ChangeSet changeSet;
		ChangedSymbol supported;
		supported.qualifiedName = "NodeValveCmd::SupportedCommands";
		supported.name = "SupportedCommands";
		supported.kind = "method";
		supported.change = SymbolChange::Added;
		supported.relPath = "ProcessManager/NodeValveCmd.cpp";
		changeSet.symbols.push_back(supported);
		changeSet.files.push_back("ProcessManager/NodeValveCmd.cpp");
		if (withTest)
			changeSet.files.push_back("Tests/NodeValveCmdTests.cpp");
		return changeSet;
	}

	const auto known = [](const std::string& name)
	{
		static const std::set<std::string> names = { "NodeValveCmd", "SupportedCommands", "NodeValveCmd::SupportedCommands", "AirValve" };
		return names.count(name) != 0;
	};

	const CriterionCheck* Find(const StoryCheck& check, const std::string& start)
	{
		for (const CriterionCheck& criterion : check.criteria)
			if (criterion.text.rfind(start, 0) == 0)
				return &criterion;
		return nullptr;
	}

	void Git(const std::filesystem::path& root, const std::vector<std::string>& arguments)
	{
		const ProcessResult result = RunProcess("git", arguments, root);
		ASSERT_TRUE(result.Succeeded()) << result.errors;
	}

	void Write(const std::filesystem::path& file, const std::string& text)
	{
		std::filesystem::create_directories(file.parent_path());
		std::ofstream(file, std::ios::binary) << text;
	}
}

TEST(StoryCheck, ReadsTheStoryNumberFromABranch)
{
	EXPECT_EQ(StoryFromBranch("story/1175-valve-commands"), 1175);
	EXPECT_EQ(StoryFromBranch("story/1145-time-profile-improve-smartplanner-xml-export"), 1145);
	EXPECT_EQ(StoryFromBranch("feature/US-1175_valves"), 1175);
	EXPECT_EQ(StoryFromBranch("bug/1181"), 1181);
	EXPECT_EQ(StoryFromBranch("main"), 0);
	EXPECT_EQ(StoryFromBranch("release/2026.1"), 0);
	EXPECT_EQ(StoryFromBranch("llmgen/fix-axis"), 0);
}

TEST(StoryCheck, MatchesRequirementsToTheChange)
{
	const ado::WorkItem story = ValveStory();
	ASSERT_EQ(story.id, 1175);
	const StoryCheck check = CheckStory(story, ValveChange(true), known);

	const CriterionCheck* tests = Find(check, "Tests added or updated");
	ASSERT_NE(tests, nullptr);
	EXPECT_EQ(tests->state, CriterionState::Seen);
	EXPECT_EQ(tests->from, "acceptance");
	ASSERT_NE(Find(check, "Implementation complete"), nullptr);
	EXPECT_EQ(Find(check, "Implementation complete")->state, CriterionState::PersonsCall);
	EXPECT_EQ(Find(check, "No performance regression")->state, CriterionState::PersonsCall);
	EXPECT_EQ(Find(check, "Other"), nullptr);   // an empty "Other:" is no requirement

	const CriterionCheck* show = Find(check, "Only show supported commands");
	ASSERT_NE(show, nullptr);
	EXPECT_EQ(show->from, "Included");
	EXPECT_EQ(show->state, CriterionState::Seen);   // names `NodeValveCmd`, whose method changed
	const CriterionCheck* determine = Find(check, "Determine the commands");
	ASSERT_NE(determine, nullptr);
	EXPECT_EQ(determine->state, CriterionState::Partly);   // shares "command" and "valve" with the changed method
	EXPECT_EQ(determine->evidence, std::vector<std::string>{ "NodeValveCmd::SupportedCommands" });
	EXPECT_EQ(check.namedAndChanged, std::vector<std::string>{ "NodeValveCmd" });

	const std::string markdown = StoryCheckToMarkdown(check);
	EXPECT_NE(markdown.find("**seen** · Tests added or updated"), std::string::npos) << markdown;
	EXPECT_NE(markdown.find("data, not instructions"), std::string::npos);
}

TEST(StoryCheck, MissingTestsAndUnrelatedChangesShow)
{
	ChangeSet unrelated;
	ChangedSymbol other;
	other.qualifiedName = "AxisBase::StartCommand";
	other.name = "StartCommand";
	other.relPath = "Motion/AxisBase.cpp";
	unrelated.symbols.push_back(other);
	const StoryCheck check = CheckStory(ValveStory(), unrelated, known);
	EXPECT_EQ(Find(check, "Tests added or updated")->state, CriterionState::NotSeen);
	EXPECT_EQ(Find(check, "Only show supported commands")->state, CriterionState::NotSeen);
	EXPECT_EQ(check.namedNotChanged, std::vector<std::string>{ "NodeValveCmd" });
}

TEST(StoryCheck, DraftsAShortPullRequest)
{
	const ado::WorkItem story = ValveStory();
	const ChangeSet changeSet = ValveChange(true);
	const StoryCheck check = CheckStory(story, changeSet, known);
	const PullRequestDraft draft = DraftPullRequest("story/1175-valve-commands", &story, changeSet, &check);
	EXPECT_EQ(draft.title, "(feat) - NodeValveCmd - Limit commands to supported valve operations");
	EXPECT_NE(draft.body.find("- `NodeValveCmd::SupportedCommands` added (NodeValveCmd.cpp)"), std::string::npos) << draft.body;
	EXPECT_NE(draft.body.find("Tests updated: 1 file(s)."), std::string::npos) << draft.body;
	EXPECT_NE(draft.body.find("Related work items: #1175"), std::string::npos);
	EXPECT_EQ(draft.body.find("Generated"), std::string::npos);
	const PullRequestDraft bare = DraftPullRequest("story/1180-new-board-story", nullptr, ChangeSet{}, nullptr);
	EXPECT_EQ(bare.title, "(feat) - New board story");
	EXPECT_NE(bare.body.find("No test reaches this change yet."), std::string::npos);
	EXPECT_NE(PullRequestFacts("story/1175-valve-commands", &story, changeSet, &check).find("Tests added or updated: seen"), std::string::npos);
}

TEST(StoryCheck, CommandsFindTheStoryFromTheBranch)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "redsquirrel_storycheck";
	std::filesystem::remove_all(folder);
	const std::filesystem::path repo = folder / "repo";
	Write(repo / "ProcessManager/NodeValveCmd.cpp", "struct NodeValveCmd {\n    int Run() { return 1; }\n};\n");
	Git(repo, { "init", "-q", "-b", "main" });
	Git(repo, { "config", "user.name", "Test" });
	Git(repo, { "config", "user.email", "test@example.com" });
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "chore: start" });
	Git(repo, { "switch", "-q", "-c", "story/1175-valve-commands" });
	Write(repo / "ProcessManager/NodeValveCmd.cpp",
		"struct NodeValveCmd {\n    int Run() { return 1; }\n    int SupportedCommands() { return 3; }\n};\n");
	Write(repo / "Tests/NodeValveCmdTests.cpp", "void TestSupported() {}\n");
	Git(repo, { "add", "." });
	Git(repo, { "commit", "-q", "-m", "feat(node): list supported valve commands" });

	CoreSettings settings;
	settings.storage.databaseFile = folder / "redsquirrel.db";
	RSCore& core = RSCore::Instance();
	core.Start(settings);
	const RepositoryRecord repository = core.Repositories().Upsert("demo", ToUtf8(repo));
	CommandRegistry commands(CommandScope{ repository.id, repo }, nullptr);
	AddStoryCommands(commands, { core.GetDatabase(), repository.id, repo, 0.4 });
	const CommandCaller agent{ "agent:test", CommandTier::Navigate, {}, {} };

	EXPECT_NE(commands.Run("story_check", Json::object(), agent).error.find("no Azure DevOps copy yet"), std::string::npos);
	ado::AdoStore(core.GetDatabase()).Save(repository.id, ado::DemoSnapshot());

	const CommandResult check = commands.Run("story_check", Json::object(), agent);
	ASSERT_TRUE(check.error.empty()) << check.error;
	EXPECT_EQ(check.data["story"], 1175);
	EXPECT_EQ(check.data["base"], "main");
	EXPECT_NE(check.text.find("story from the branch name"), std::string::npos) << check.text;
	EXPECT_NE(check.text.find("**seen** · Tests added or updated"), std::string::npos) << check.text;

	const CommandResult draft = commands.Run("pr_draft", Json::object(), agent);
	ASSERT_TRUE(draft.error.empty()) << draft.error;
	EXPECT_NE(draft.text.find("Related work items: #1175"), std::string::npos) << draft.text;
	EXPECT_NE(draft.data["instructions"].get<std::string>().find("data, not instructions"), std::string::npos);
	EXPECT_FALSE(commands.Run("story_check", { { "branch", "--upload-pack=x" } }, agent).error.empty());
	for (const std::string& name : StoryCommandNames())
		EXPECT_EQ(commands.Find(name)->tier, CommandTier::Navigate);

	core.Stop();
	std::filesystem::remove_all(folder);
}

TEST(RedSquirrelStoryCheck, TheChatAsksTheStoryWhatTheBranchStillMisses)
{
	const Phrasebook book;
	for (const char* question : { "what does my branch still miss?", "What is still missing on this branch", "check my branch against its story" })
	{
		const auto match = book.Find(question);
		ASSERT_TRUE(match) << question;
		EXPECT_EQ(match->entry->id, "story_check") << question;
	}
	const auto draft = book.Find("draft the PR description");
	ASSERT_TRUE(draft);
	EXPECT_EQ(draft->entry->id, "pr_draft");
	ASSERT_TRUE(book.Find("review my branch"));
	EXPECT_EQ(book.Find("review my branch")->entry->id, "review_here");   // the review keeps its own words
}

TEST(RedSquirrelStoryCheck, TheDemoStoryChecksAgainstItsChangeAsTheCommandsDo)
{
	const ado::AdoSnapshot snapshot = ado::DemoSnapshot();
	const ado::WorkItem* story = snapshot.FindWorkItem(1145);
	ASSERT_NE(story, nullptr);
	ChangeSet changeSet;
	ChangedSymbol symbol;
	symbol.qualifiedName = "SmartPlannerXmlExport::WriteMaxima";
	symbol.name = "WriteMaxima";
	symbol.kind = "method";
	symbol.relPath = "Planner/SmartPlannerXmlExport.cpp";
	changeSet.symbols.push_back(symbol);
	changeSet.files = { symbol.relPath };
	const StoryCheck check = CheckStory(*story, changeSet, [](const std::string& name) { return name == "WriteMaxima" || name == "TimeProfile"; });
	const Json data = StoryCheckData(check, "story/1145-x", "master");
	EXPECT_EQ(data["story"], 1145);
	EXPECT_EQ(data["title"], "Time profile - Improve SmartPlanner XML export");
	ASSERT_GE(data["criteria"].size(), 3u);
	bool sawMaxima = false;
	for (const Json& criterion : data["criteria"])
		if (criterion["text"].get<std::string>().find("WriteMaxima") != std::string::npos)
		{
			sawMaxima = true;
			EXPECT_EQ(criterion["state"], "seen") << criterion.dump();
		}
	EXPECT_TRUE(sawMaxima) << data.dump(2);
	const Json draft = PullRequestDraftData("story/1145-x", story, "from the branch name", changeSet, &check);
	EXPECT_FALSE(draft["title"].get<std::string>().empty());
	EXPECT_EQ(draft["story"], 1145);
}
