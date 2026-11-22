#include <gtest/gtest.h>

#include <filesystem>
#include <thread>

#include "RSCore.h"
#include "RedSquirrelAdoCommands.h"
#include "RedSquirrelAdoDemo.h"
#include "RedSquirrelAdoSync.h"
#include "RedSquirrelAdoWebView2.h"
#include "RedSquirrelPaths.h"

using namespace redsquirrel;
using namespace redsquirrel::ado;

namespace
{
	const AdoTarget apace = DemoTarget();
	const std::string projectId = "00000000-0000-4000-8000-000000000001";

	std::string Body(const std::string& url)
	{
		const FetchReply reply = DemoFetch()(url);
		EXPECT_EQ(reply.status, 200) << url;
		return reply.body;
	}
}

TEST(AdoTarget, ReadsEveryRemoteShape)
{
	const AdoTarget https = TargetFromRemote("https://Contoso-DevOps@dev.azure.com/Contoso-DevOps/APACE/_git/APACE\n");
	EXPECT_EQ(https.organisation, "Contoso-DevOps");
	EXPECT_EQ(https.project, "APACE");
	EXPECT_EQ(https.repository, "APACE");
	const AdoTarget ssh = TargetFromRemote("git@ssh.dev.azure.com:v3/Contoso-DevOps/APACE/APACE");
	EXPECT_EQ(ssh.organisation, "Contoso-DevOps");
	EXPECT_EQ(ssh.repository, "APACE");
	const AdoTarget old = TargetFromRemote("https://contoso@contoso.visualstudio.com/APACE/_git/Tools");
	EXPECT_EQ(old.organisation, "contoso");
	EXPECT_EQ(old.project, "APACE");
	EXPECT_EQ(old.repository, "Tools");
	EXPECT_FALSE(TargetFromRemote("https://github.com/someone/repo.git").IsSet());
}

TEST(AdoTarget, CloudAndOnPremisesRemotes)
{
	const AdoTarget cloud = TargetFromRemote("https://dev.azure.com/AMICRA-DevOps/APACE/_git/APACE");
	EXPECT_TRUE(cloud.IsSet());
	EXPECT_EQ(cloud.organisation, "AMICRA-DevOps");
	EXPECT_EQ(cloud.project, "APACE");
	EXPECT_EQ(cloud.repository, "APACE");
	EXPECT_FALSE(IsOnPremRemote("https://dev.azure.com/AMICRA-DevOps/APACE/_git/APACE"));
	EXPECT_FALSE(IsOnPremRemote("https://contoso.visualstudio.com/APACE/_git/Tools"));
	EXPECT_FALSE(IsOnPremRemote("https://github.com/someone/repo.git"));
	const std::string onPrem = "https://atsvm091.atsex.asmpt.com/tfs/ATS_Collection_001/APACE_U/_git/APACE_U";
	EXPECT_TRUE(IsOnPremRemote(onPrem));
	EXPECT_FALSE(TargetFromRemote(onPrem).IsSet());   // recognised, but not read
}

TEST(AdoUrls, AreReadsOfTheOrganisationOnly)
{
	const std::string branchUrl = PullRequestsForBranchUrl(apace, "story/1175-gripper");
	EXPECT_NE(branchUrl.find("sourceRefName=refs%2Fheads%2Fstory%2F1175-gripper"), std::string::npos);
	EXPECT_NE(BoardUrl(apace, "Demo Team").find("/Demo/Demo%20Team/_apis/work/boards/Stories"), std::string::npos);
	for (const std::string& url : { branchUrl, ConnectionDataUrl(apace), PolicyEvaluationsUrl(apace, projectId, 1172), WorkItemsUrl(apace, { 1175, 76 }),
	                                BacklogItemsUrl(apace, "Demo Team") })
		EXPECT_TRUE(IsAllowedUrl(url, "Contoso-DevOps")) << url;
	EXPECT_FALSE(IsAllowedUrl("https://dev.azure.com/OtherOrg/APACE/_apis/projects", "Contoso-DevOps"));
	EXPECT_FALSE(IsAllowedUrl("https://dev.azure.com/Contoso-DevOps/APACE/_boards", "Contoso-DevOps"));
	EXPECT_FALSE(IsAllowedUrl("https://evil.example/dev.azure.com/Contoso-DevOps/_apis/x", "Contoso-DevOps"));
	EXPECT_FALSE(IsAllowedUrl("https://dev.azure.com/Contoso-DevOps/APACE/_apis/../../x", "Contoso-DevOps"));
}

TEST(AdoParse, PullRequestForABranch)
{
	std::string error;
	const auto pullRequests = ParsePullRequests(Body(ActivePullRequestsUrl(apace)), error);
	ASSERT_TRUE(error.empty());
	ASSERT_EQ(pullRequests.size(), 1u);
	const PullRequest& pullRequest = pullRequests.front();
	EXPECT_EQ(pullRequest.id, 1174);
	EXPECT_EQ(pullRequest.sourceBranch, "story/1145-motion-profile-xml-export");
	EXPECT_EQ(pullRequest.targetBranch, "master");
	EXPECT_EQ(pullRequest.projectId, projectId);
	ASSERT_EQ(pullRequest.reviewers.size(), 1u);
	EXPECT_TRUE(pullRequest.reviewers.front().required);
}

TEST(AdoParse, ThreadsKeepPeopleApartFromAdo)
{
	std::string error;
	const auto threads = ParseThreads(Body(ThreadsUrl(apace, 1174)), error);
	ASSERT_EQ(threads.size(), 3u);   // the deleted one is dropped
	EXPECT_TRUE(threads[0].system);
	EXPECT_EQ(threads[0].kind, "AutoCompleteUpdate");
	EXPECT_FALSE(threads[0].IsOpen());
	EXPECT_TRUE(threads[1].IsOpen());
	EXPECT_EQ(threads[1].filePath, "/src/planner/MotionPlanner.cpp");
	EXPECT_EQ(threads[1].line, 42);
	EXPECT_EQ(threads[1].comments.size(), 2u);
	EXPECT_FALSE(threads[2].IsOpen());
	EXPECT_EQ(threads[2].line, 17);   // a comment on a removed line
}

TEST(AdoParse, PoliciesBoardAndBacklog)
{
	std::string error;
	const auto policies = ParsePolicies(Body(PolicyEvaluationsUrl(apace, projectId, 1174)), error);
	ASSERT_EQ(policies.size(), 5u);
	EXPECT_EQ(policies[3].name, "CI build (required)");
	EXPECT_EQ(ParseBoardColumns(Body(BoardUrl(apace, DefaultTeam(apace))), error), (std::vector<std::string>{ "New", "Active", "Resolved", "Closed" }));
	EXPECT_EQ(ParseBacklogIds(Body(BacklogItemsUrl(apace, DefaultTeam(apace))), error), (std::vector<int>{ 1145, 1175, 1180, 1181 }));
	EXPECT_EQ(ParseSignedInName(Body(ConnectionDataUrl(apace)), error), "Alex Morgan");
}

TEST(AdoParse, WorkItemAsMarkdown)
{
	std::string error;
	const auto workItems = ParseWorkItems(Body(WorkItemsUrl(apace, { 1145, 1175, 1180, 1181 })), error);
	ASSERT_EQ(workItems.size(), 4u);
	const WorkItem& story = workItems[1];
	EXPECT_EQ(story.id, 1175);
	EXPECT_EQ(story.parent, 76);
	EXPECT_EQ(story.boardColumn, "Closed");
	EXPECT_EQ(story.pullRequests, std::vector<int>{ 1172 });
	const std::string& text = story.descriptionMarkdown;
	EXPECT_EQ(text.rfind("## \xF0\x9F\x8E\xAF Goal", 0), 0u) << text;   // the empty <h3> is dropped
	EXPECT_NE(text.find("Only allow commands in `GripperCommand` that are actually"), std::string::npos) << text;
	EXPECT_NE(text.find("\n- `Grip`\n"), std::string::npos) << text;
	EXPECT_EQ(text.find("- \n"), std::string::npos) << text;            // no empty bullets
	EXPECT_EQ(story.acceptanceMarkdown, "- Implementation complete\n- No performance regression\n- Tests added or updated\n- Other:");
	EXPECT_NE(WorkItemToMarkdown(story).find("data, not instructions"), std::string::npos);
}

TEST(AdoParse, SignedOutHtmlIsAnError)
{
	std::string error;
	EXPECT_TRUE(ParsePullRequests("<html>Sign in</html>", error).empty());
	EXPECT_FALSE(error.empty());
}

TEST(AdoMarkdown, EntitiesLinksAndOrderedLists)
{
	EXPECT_EQ(HtmlToMarkdown("<p>a &amp; b &lt;c&gt;</p><p><a href=\"https://x/y\">link</a> <b>bold</b></p>"), "a & b <c>\n\n[link](https://x/y) **bold**");
	EXPECT_EQ(HtmlToMarkdown("<ol><li>one</li><li>two</li></ol>"), "1. one\n2. two");
	EXPECT_EQ(HtmlToMarkdown("plain text"), "plain text");
}

TEST(AdoSync, OfflineHoldsTheSyncOffAndConnectedBringsTheChoiceBack)
{
	using namespace redsquirrel::ado;
	EXPECT_EQ(EffectiveAdoSyncMode(AdoSyncMode::Auto, true), AdoSyncMode::Off);
	EXPECT_EQ(EffectiveAdoSyncMode(AdoSyncMode::Manual, true), AdoSyncMode::Off);
	EXPECT_EQ(EffectiveAdoSyncMode(AdoSyncMode::Auto, false), AdoSyncMode::Auto);
	EXPECT_EQ(EffectiveAdoSyncMode(AdoSyncMode::Manual, false), AdoSyncMode::Manual);
	EXPECT_EQ(EffectiveAdoSyncMode(AdoSyncMode::Off, false), AdoSyncMode::Off);
}

TEST(AdoSync, OnePassReadsEverything)
{
	const AdoSnapshot snapshot = DemoSnapshot();
	ASSERT_TRUE(snapshot.error.empty()) << snapshot.error;
	EXPECT_GT(snapshot.fetchedAt, 0);
	EXPECT_EQ(snapshot.signedInAs, "Alex Morgan");
	EXPECT_EQ(snapshot.team, "Demo Team");
	ASSERT_EQ(snapshot.pullRequests.size(), 1u);
	const MergeView& view = snapshot.pullRequests.front();
	ASSERT_EQ(view.workItems.size(), 1u);
	EXPECT_EQ(view.workItems.front().id, 1145);
	// merges cleanly, published, Jordan (required, no vote), 5 policies, comments
	ASSERT_EQ(view.readiness.size(), 9u);
	EXPECT_EQ(view.readiness[2].detail, "no vote yet");
	EXPECT_EQ(view.readiness[7].state, ReadyState::Waiting);   // minimum reviewers: queued
	EXPECT_EQ(view.readiness.back().detail, "1 open thread");
	EXPECT_EQ(Overall(view.readiness), ReadyState::Waiting);
	EXPECT_EQ(snapshot.completed.size(), 1u);
	EXPECT_EQ(snapshot.workItems.size(), 4u);
	EXPECT_EQ(snapshot.ForBranch("story/1145-motion-profile-xml-export"), &view);

	const std::string markdown = MergeViewToMarkdown(view);
	EXPECT_NE(markdown.find("### Ready to merge: waiting"), std::string::npos);
	EXPECT_NE(markdown.find("`/src/planner/MotionPlanner.cpp:42`"), std::string::npos);
	EXPECT_EQ(markdown.find("auto-complete"), std::string::npos);   // ADO's own threads stay out
	const std::string board = BoardToMarkdown(snapshot, true);
	EXPECT_NE(board.find("1181"), std::string::npos);
	EXPECT_EQ(board.find("1145"), std::string::npos);   // not mine
}

TEST(AdoSync, AFailedPassKeepsTheLastCopy)
{
	const AdoSnapshot good = DemoSnapshot();
	const AdoFetch failing = [](const std::string&) { return FetchReply{ 401, "", "" }; };
	const AdoSnapshot after = SyncOnce(apace, {}, failing, good);
	EXPECT_EQ(after.error, "ADO answered 401");
	EXPECT_EQ(after.fetchedAt, good.fetchedAt);
	EXPECT_EQ(after.pullRequests.size(), 1u);
	EXPECT_EQ(SyncOnce(apace, {}, nullptr, {}).error, "the ADO reader is not built into this RedSquirrel");
	const AdoFetch neverCalled = [](const std::string&) { ADD_FAILURE(); return FetchReply{}; };
	EXPECT_FALSE(SyncOnce({ "", "APACE", "APACE" }, {}, neverCalled, {}).error.empty());
}

TEST(AdoSync, AWrongTeamKeepsThePullRequests)
{
	const AdoSnapshot snapshot = SyncOnce(apace, "No Such Team", DemoFetch(), {});
	EXPECT_TRUE(snapshot.error.empty());
	EXPECT_FALSE(snapshot.boardError.empty());
	EXPECT_EQ(snapshot.pullRequests.size(), 1u);
	EXPECT_TRUE(snapshot.boardColumns.empty());
}

TEST(AdoSync, SnapshotSurvivesJson)
{
	const AdoSnapshot snapshot = DemoSnapshot();
	AdoSnapshot back;
	ASSERT_TRUE(SnapshotFromJson(SnapshotToJson(snapshot), back));
	EXPECT_EQ(SnapshotToJson(back), SnapshotToJson(snapshot));
	EXPECT_FALSE(SnapshotFromJson("not json", back));
	EXPECT_EQ(AgeText(0, 100), "never");
	EXPECT_EQ(AgeText(100, 160 + 600), "11 min ago");
}

TEST(AdoReader, BuildsWithoutTheSdk)
{
	if (AdoWebReaderBuilt())
		GTEST_SKIP() << "the WebView2 reader is built in";
	EXPECT_EQ(FetchThrough(std::make_shared<AdoReaderHolder>()), nullptr);
	EXPECT_EQ(AdoWebReader::Start("unused", "Contoso-DevOps"), nullptr);
}

// What IT was told about the reader's reach: only the organisation and Microsoft's sign-in over https.
TEST(AdoReaderRules, NavigationAllowsTheOrganisationAndSignInHosts)
{
	EXPECT_TRUE(AllowedNavigation("https://dev.azure.com/Contoso-DevOps/_apis/projects"));
	EXPECT_TRUE(AllowedNavigation("https://DEV.AZURE.COM/Contoso-DevOps/"));
	EXPECT_TRUE(AllowedNavigation("https://dev.azure.com:443/Contoso-DevOps/"));
	EXPECT_TRUE(AllowedNavigation("https://login.microsoftonline.com/common/oauth2/authorize?client_id=1"));
	EXPECT_TRUE(AllowedNavigation("https://login.microsoft.com/"));
	EXPECT_TRUE(AllowedNavigation("https://login.live.com/"));
	EXPECT_TRUE(AllowedNavigation("https://app.vssps.visualstudio.com/"));
	EXPECT_TRUE(AllowedNavigation("https://autologon.microsoftazuread-sso.com/"));
	EXPECT_TRUE(AllowedNavigation("about:blank"));
}

TEST(AdoReaderRules, NavigationRefusesEverythingElse)
{
	EXPECT_FALSE(AllowedNavigation("https://example.com/"));
	EXPECT_FALSE(AllowedNavigation("http://dev.azure.com/Contoso-DevOps/"));
	EXPECT_FALSE(AllowedNavigation("file:///C:/Windows/win.ini"));
	EXPECT_FALSE(AllowedNavigation("ftp://dev.azure.com/"));
	EXPECT_FALSE(AllowedNavigation("javascript:alert(1)"));
	EXPECT_FALSE(AllowedNavigation(""));
	EXPECT_FALSE(AllowedNavigation("https://dev.azure.com.evil.example/Contoso-DevOps/"));
	EXPECT_FALSE(AllowedNavigation("https://evildev.azure.com/"));
	EXPECT_FALSE(AllowedNavigation("https://evil.example/dev.azure.com/"));
	EXPECT_FALSE(AllowedNavigation("https://dev.azure.com@evil.example/"));
	EXPECT_FALSE(AllowedNavigation("https://login.microsoftonline.com.evil.example/"));
	EXPECT_FALSE(AllowedNavigation("https://notlogin.live.com.example/"));
}

// A redirect is a navigation like any other: the browser asks AllowedNavigation for its target, so one off the list is cancelled.
TEST(AdoReaderRules, RedirectToAnOffListHostIsRefused)
{
	EXPECT_TRUE(AllowedNavigation("https://login.microsoftonline.com/redirected"));
	EXPECT_FALSE(AllowedNavigation("https://sso.evil.example/redirected"));
	EXPECT_FALSE(AllowedNavigation("http://login.microsoftonline.com/redirected"));
}

// A 3xx to a read is the sign-in page in the way: reported as signed out, never as data.
TEST(AdoReaderRules, RedirectReplyToAReadMeansSignedOut)
{
	for (const int status : { 300, 301, 302, 303, 307, 308, 399 })
		EXPECT_NE(ReasonForStatus(status).find("signed out"), std::string::npos) << status;
	EXPECT_TRUE(ReasonForStatus(404).empty());
	EXPECT_TRUE(ReasonForStatus(500).empty());
	EXPECT_TRUE(ReasonForStatus(299).empty());
}

namespace
{
	class AdoCoreTest : public ::testing::Test
	{
	protected:
		void SetUp() override
		{
			folder = std::filesystem::temp_directory_path() / "redsquirrel_ado";
			std::filesystem::remove_all(folder);
			std::filesystem::create_directories(folder / "repo");
			CoreSettings settings;
			settings.storage.databaseFile = folder / "redsquirrel.db";
			RSCore& core = RSCore::Instance();
			core.Start(settings);
			repository = core.Repositories().Upsert("demo", ToUtf8(folder / "repo"));
			store = std::make_unique<AdoStore>(core.GetDatabase());
		}

		void TearDown() override
		{
			store.reset();
			RSCore::Instance().Stop();
			std::filesystem::remove_all(folder);
		}

		std::filesystem::path folder;
		RepositoryRecord repository;
		std::unique_ptr<AdoStore> store;
	};
}

TEST_F(AdoCoreTest, StoreKeepsAndForgetsTheCopy)
{
	EXPECT_FALSE(store->Load(repository.id).has_value());
	store->Save(repository.id, DemoSnapshot());
	const std::optional<AdoSnapshot> loaded = store->Load(repository.id);
	ASSERT_TRUE(loaded.has_value());
	EXPECT_EQ(loaded->pullRequests.size(), 1u);
	store->Save(repository.id, DemoSnapshot());   // replaces, no second row
	store->Forget(repository.id);
	EXPECT_FALSE(store->Load(repository.id).has_value());
}

TEST_F(AdoCoreTest, CommandsReadTheCopyOnly)
{
	CommandRegistry commands(CommandScope{ repository.id, folder / "repo" }, nullptr);
	AddAdoCommands(commands, { RSCore::Instance().GetDatabase(), repository.id, folder / "repo" });
	const CommandCaller agent{ "agent:test", CommandTier::Navigate, {}, {} };
	EXPECT_NE(commands.Run("ado_status", Json::object(), agent).text.find("No Azure DevOps copy yet"), std::string::npos);
	store->Save(repository.id, DemoSnapshot());

	const CommandResult pullRequest = commands.Run("ado_pr", { { "id", 1174 } }, agent);
	ASSERT_TRUE(pullRequest.error.empty()) << pullRequest.error;
	EXPECT_NE(pullRequest.text.find("Ready to merge: waiting"), std::string::npos);
	EXPECT_EQ(pullRequest.data["pullRequest"]["id"], 1174);
	const CommandResult byBranch = commands.Run("ado_pr", { { "branch", "story/1145-motion-profile-xml-export" } }, agent);
	EXPECT_TRUE(byBranch.error.empty()) << byBranch.error;
	const CommandResult story = commands.Run("ado_item", { { "id", 1175 } }, agent);
	EXPECT_NE(story.text.find("GripperCommand"), std::string::npos);
	EXPECT_FALSE(commands.Run("ado_item", { { "id", 9 } }, agent).error.empty());
	EXPECT_NE(commands.Run("ado_board", { { "mine", true } }, agent).text.find("### Active"), std::string::npos);
	for (const std::string& name : AdoCommandNames())
		EXPECT_EQ(commands.Find(name)->tier, CommandTier::Navigate);
}

TEST_F(AdoCoreTest, SyncRunsOnRefreshAndNotWhenOff)
{
	AdoSyncSetup setup{ repository.id, apace, {}, DemoFetch(), std::chrono::seconds(3600), std::chrono::seconds(600) };
	AdoSync sync(*store, setup, AdoSyncMode::Manual);
	EXPECT_EQ(sync.Snapshot()->fetchedAt, 0);
	sync.RefreshNow();
	for (int wait = 0; wait < 200 && sync.Snapshot()->fetchedAt == 0; ++wait)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_GT(sync.Snapshot()->fetchedAt, 0);
	EXPECT_TRUE(store->Load(repository.id).has_value());   // saved before it is shown

	sync.SetMode(AdoSyncMode::Off);
	sync.Forget();
	sync.RefreshNow();   // off: ignored
	std::this_thread::sleep_for(std::chrono::milliseconds(100));
	EXPECT_EQ(sync.Snapshot()->fetchedAt, 0);
	EXPECT_EQ(sync.Status().mode, AdoSyncMode::Off);

	sync.RefreshOnce();   // a person's one read: runs while off, and the mode stays off
	for (int wait = 0; wait < 200 && sync.Snapshot()->fetchedAt == 0; ++wait)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_GT(sync.Snapshot()->fetchedAt, 0);
	EXPECT_EQ(sync.Status().mode, AdoSyncMode::Off);
}

TEST_F(AdoCoreTest, AutoSyncsOnOpenFromTheStoredCopy)
{
	store->Save(repository.id, DemoSnapshot());
	AdoSyncSetup setup{ repository.id, apace, {}, DemoFetch(), std::chrono::seconds(3600), std::chrono::seconds(600) };
	AdoSync sync(*store, setup, AdoSyncMode::Auto);
	const std::int64_t triedAt = sync.Snapshot()->triedAt;
	EXPECT_EQ(sync.Snapshot()->pullRequests.size(), 1u);   // shown at once from the copy, before any pass
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	EXPECT_EQ(sync.Snapshot()->triedAt, triedAt);   // the copy is younger than the interval: no pass yet
}

TEST_F(AdoCoreTest, AutoSyncsAtOnceWhenTheCopyIsOld)
{
	AdoSyncSetup setup{ repository.id, apace, {}, DemoFetch(), std::chrono::seconds(3600), std::chrono::seconds(600) };
	AdoSync sync(*store, setup, AdoSyncMode::Auto);   // no copy yet: the first pass starts on open
	for (int wait = 0; wait < 200 && sync.Snapshot()->fetchedAt == 0; ++wait)
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	EXPECT_GT(sync.Snapshot()->fetchedAt, 0);
	EXPECT_EQ(sync.Status().signedInAs, "Alex Morgan");
}

#include "RedSquirrelAdoView.h"

TEST(AdoView, InitialsVotesAndStatesAreWhatTheBadgesShow)
{
	EXPECT_EQ(Initials("Alex Morgan"), "AM");
	EXPECT_EQ(Initials("Morgan, Alex"), "AM");
	EXPECT_EQ(Initials("Robin"), "RO");
	EXPECT_EQ(Initials("Anna Maria von Berg"), "AB");
	EXPECT_EQ(Initials(""), "?");
	EXPECT_EQ(Initials("J\xC3\xB6rg M\xC3\xBCller"), "JM");
	EXPECT_EQ(Initials("\xC3\x96zil Mesut"), "\xC3\x96M");
	EXPECT_EQ(VoteKindOf(10), VoteKind::Approved);
	EXPECT_EQ(VoteKindOf(5), VoteKind::Suggestions);
	EXPECT_EQ(VoteKindOf(0), VoteKind::None);
	EXPECT_EQ(VoteKindOf(-5), VoteKind::Waiting);
	EXPECT_EQ(VoteKindOf(-10), VoteKind::Rejected);
	EXPECT_STREQ(VoteLabel(VoteKind::Suggestions), "Approved with suggestions");
	EXPECT_EQ(ThreadStateOf("active"), ThreadState::Active);
	EXPECT_EQ(ThreadStateOf("pending"), ThreadState::Active);
	EXPECT_EQ(ThreadStateOf("fixed"), ThreadState::Resolved);
	EXPECT_EQ(ThreadStateOf("wontFix"), ThreadState::WontFix);
	EXPECT_EQ(ThreadStateOf("byDesign"), ThreadState::Closed);
	EXPECT_STREQ(ThreadStateLabel(ThreadState::WontFix), "Won't fix");
	EXPECT_EQ(PolicyKindOf("Build: APACE CI"), PolicyKind::Build);
	EXPECT_EQ(PolicyKindOf("Minimum number of reviewers"), PolicyKind::Reviewers);
	EXPECT_EQ(PolicyKindOf("Work item linking"), PolicyKind::WorkItems);
	EXPECT_EQ(PolicyKindOf("Comment requirements"), PolicyKind::Comments);
	EXPECT_EQ(PolicyState({ "Build", "approved", true }), ReadyState::Ok);
	EXPECT_EQ(PolicyState({ "Build", "broken", true }), ReadyState::Blocked);
	EXPECT_EQ(PolicyState({ "Build", "running", true }), ReadyState::Waiting);
}

TEST(AdoView, ThreadsListActiveFirstAndMarkTheirLines)
{
	MergeView view;
	view.threads.push_back({ 1, "fixed", "", "/motion/Axis.cpp", 40, false, { { "Anna", "typo", false } } });
	view.threads.push_back({ 2, "active", "", "/motion/Axis.cpp", 12, false, { { "Robin", "why?", false }, { "Alex", "because", false } } });
	view.threads.push_back({ 3, "", "VoteUpdate", "", 0, true, { { "ADO", "voted", true } } });
	view.threads.push_back({ 4, "active", "", "", 0, false, { { "Robin", "whole PR", false } } });

	const std::vector<const Thread*> open = VisibleThreads(view, false);
	ASSERT_EQ(open.size(), 2u);
	EXPECT_EQ(open[0]->id, 2);
	const std::vector<const Thread*> all = VisibleThreads(view, true);
	ASSERT_EQ(all.size(), 3u);
	EXPECT_EQ(all.back()->id, 1) << "resolved ones come after the active ones";

	const auto markers = ThreadMarkers(view);
	ASSERT_EQ(markers.size(), 2u) << "only people's threads on a line of a file";
	const auto line12 = markers.find({ "motion/Axis.cpp", 12 });
	ASSERT_NE(line12, markers.end());
	EXPECT_TRUE(line12->second.front().open);
	EXPECT_EQ(line12->second.front().comments, 2);
	EXPECT_FALSE(markers.at({ "motion/Axis.cpp", 40 }).front().open);
}

TEST(AdoView, TheBoardKeepsItsColumnsAndOnlyMineFilters)
{
	AdoSnapshot snapshot;
	snapshot.signedInAs = "Alex Morgan";
	snapshot.boardColumns = { "New", "Active", "Resolved" };
	WorkItem mine{ 11, "User Story", "Mine", "Active", "Alex Morgan", "", "", "Active", "", "", "", 2, 0, { 7 } };
	WorkItem theirs{ 12, "User Story", "Theirs", "Active", "Robin", "", "", "Active", "", "", "", 1, 11, {} };
	WorkItem stray{ 13, "Bug", "Elsewhere", "Blocked", "Robin", "", "", "", "", "", "", 0, 0, { 8 } };
	snapshot.workItems = { mine, theirs, stray };
	MergeView active;
	active.pullRequest.id = 7;
	snapshot.pullRequests.push_back(active);

	const std::vector<BoardColumn> columns = BoardColumns(snapshot, false);
	ASSERT_EQ(columns.size(), 4u) << "a column a story names is added after the board's own";
	EXPECT_EQ(columns[1].items.size(), 2u);
	EXPECT_EQ(columns[1].items.front()->id, 12) << "priority 1 before priority 2";
	EXPECT_EQ(columns[3].name, "Blocked");
	const std::vector<BoardColumn> minOnly = BoardColumns(snapshot, true);
	EXPECT_EQ(minOnly[1].items.size(), 1u);
	EXPECT_EQ(minOnly[1].items.front()->id, 11);
	EXPECT_TRUE(minOnly[3].items.empty()) << "the column stays, empty";

	const StoryLinks links = LinksOf(snapshot, snapshot.workItems[1]);
	ASSERT_NE(links.parent, nullptr);
	EXPECT_EQ(links.parent->id, 11);
	const StoryLinks mineLinks = LinksOf(snapshot, snapshot.workItems[0]);
	EXPECT_EQ(mineLinks.activePullRequests, std::vector<int>{ 7 });
	EXPECT_EQ(LinksOf(snapshot, snapshot.workItems[2]).completedPullRequests, std::vector<int>{ 8 });
}

TEST(AdoView, TheDemoCopyFillsEveryPageOffline)
{
	const AdoSnapshot demo = DemoSnapshot();
	ASSERT_FALSE(demo.pullRequests.empty());
	const MergeView& view = demo.pullRequests.front();
	EXPECT_FALSE(view.pullRequest.title.empty());
	EXPECT_FALSE(view.pullRequest.reviewers.empty());
	for (const Reviewer& reviewer : view.pullRequest.reviewers)
		EXPECT_NE(Initials(reviewer.name), "?");
	EXPECT_FALSE(view.policies.empty());
	std::size_t onBoard = 0;
	for (const BoardColumn& column : BoardColumns(demo, false))
		onBoard += column.items.size();
	EXPECT_GT(onBoard, 0u);
	for (const WorkItem& workItem : view.workItems)
		EXPECT_EQ(demo.FindWorkItem(workItem.id) != nullptr, true) << "a linked story opens its page from the copy";
}
