#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>

#include "RedSquirrelAdo.h"
#include "RedSquirrelAdoRecorded.h"

using namespace redsquirrel::ado;

namespace
{
	const std::filesystem::path worldFolder = REDSQUIRREL_WORLD_ADO;

	AdoTarget WorldTarget()
	{
		return DemoTarget();
	}
}

TEST(AdoReplay, FileNameIsReadableAndShortWithAHashOfTheUrl)
{
	const std::string name = RecordedFileName("https://dev.azure.com/Org/Proj/_apis/git/repositories/R/pullRequests/2101/threads?api-version=7.1");
	EXPECT_EQ(name.rfind("2101_threads-", 0), 0u);
	EXPECT_EQ(name.size(), std::string("2101_threads-").size() + 12);
	EXPECT_NE(name, RecordedFileName("https://dev.azure.com/Org/Proj/_apis/git/repositories/R/pullRequests/2101/threads?api-version=7.0"));
	EXPECT_EQ(name, RecordedFileName("https://dev.azure.com/Org/Proj/_apis/git/repositories/R/pullRequests/2101/threads?api-version=7.1"));
	EXPECT_EQ(RecordedFileName("https://dev.azure.com"), "");
	EXPECT_LE(RecordedFileName("https://dev.azure.com/" + std::string(300, 'a') + "/" + std::string(300, 'b') + "?x=1").size(), 53u);
	for (const auto& entry : std::filesystem::directory_iterator(worldFolder))
		EXPECT_LE(entry.path().filename().string().size(), 53u) << entry.path();
}

TEST(AdoReplay, UnknownUrlsAre404)
{
	const AdoFetch fetch = RecordedFetch(worldFolder);
	const FetchReply unknown = fetch("https://dev.azure.com/Contoso-DevOps/Demo/_apis/git/repositories/Demo/pullrequests/9999?api-version=7.1");
	EXPECT_EQ(unknown.status, 404);
	EXPECT_TRUE(unknown.body.empty());
	EXPECT_EQ(fetch("https://dev.azure.com").status, 404);
	EXPECT_EQ(RecordedFetch(worldFolder / "no-such-folder")(ConnectionDataUrl(WorldTarget())).status, 404);
	const FetchReply known = fetch(ConnectionDataUrl(WorldTarget()));
	EXPECT_EQ(known.status, 200);
	EXPECT_NE(known.body.find("Alex Morgan"), std::string::npos);
}

TEST(AdoReplay, ReadsWhatIsInTheFolderNow)
{
	const std::filesystem::path folder = std::filesystem::temp_directory_path() / "rs_ado_replay_now";
	std::filesystem::remove_all(folder);
	std::filesystem::create_directories(folder);
	const AdoFetch fetch = RecordedFetch(folder);
	const std::string url = ConnectionDataUrl(WorldTarget());
	EXPECT_EQ(fetch(url).status, 404);
	std::ofstream(folder / RecordedFileName(url), std::ios::binary) << "{\"authenticatedUser\":{\"providerDisplayName\":\"Test Person\"}}";
	const FetchReply reply = fetch(url);
	EXPECT_EQ(reply.status, 200);
	EXPECT_NE(reply.body.find("Test Person"), std::string::npos);
	std::filesystem::remove_all(folder);
}

TEST(AdoReplay, WorldFolderGivesItsPullRequestsAndStories)
{
	const AdoSnapshot snapshot = SyncOnce(WorldTarget(), {}, RecordedFetch(worldFolder), {});
	ASSERT_TRUE(snapshot.error.empty()) << snapshot.error;
	EXPECT_TRUE(snapshot.boardError.empty()) << snapshot.boardError;
	EXPECT_EQ(snapshot.signedInAs, "Alex Morgan");
	// The bigger world: PRs 2101-2108 (2108 completed), each with its story.
	ASSERT_GE(snapshot.pullRequests.size(), 7u);
	ASSERT_GE(snapshot.workItems.size(), 7u);
	EXPECT_GE(snapshot.completed.size(), 1u);
	for (const int id : { 2106, 2107 })
		EXPECT_NE(snapshot.FindPullRequest(id), nullptr) << id;

	const char* const branches[] = { "story/2101-retrigger", "story/2102-valve-cmd", "bugfix/2103-empty", "story/2104-shortest-path", "feature/2105-timing-log" };
	for (int index = 0; index < 5; ++index)
	{
		const MergeView* view = snapshot.FindPullRequest(2101 + index);
		ASSERT_NE(view, nullptr) << index;
		EXPECT_EQ(view->pullRequest.sourceBranch, branches[index]);
		EXPECT_EQ(snapshot.ForBranch(branches[index]), view);
		ASSERT_EQ(view->workItems.size(), 1u) << index;
		EXPECT_EQ(view->workItems.front().id, 2101 + index);
		EXPECT_FALSE(view->workItems.front().title.empty());
		EXPECT_FALSE(view->workItems.front().acceptanceMarkdown.empty());
		EXPECT_FALSE(view->policies.empty());
	}
	EXPECT_EQ(snapshot.FindPullRequest(2102)->pullRequest.mergeStatus, "conflicts");

	// I review 2104 and 2105; the stories assigned to me are 2104 and my draft's 2107.
	for (const int id : { 2104, 2105 })
	{
		const auto& reviewers = snapshot.FindPullRequest(id)->pullRequest.reviewers;
		EXPECT_TRUE(std::any_of(reviewers.begin(), reviewers.end(), [](const Reviewer& reviewer) { return reviewer.name == "Alex Morgan"; })) << id;
	}
	std::vector<int> mine;
	for (const WorkItem& workItem : snapshot.workItems)
		if (workItem.assignedTo == snapshot.signedInAs)
			mine.push_back(workItem.id);
	EXPECT_EQ(mine, (std::vector<int>{ 2104, 2107 }));
}

TEST(AdoReplay, EachPullRequestLoadsAloneByBranchAndById)
{
	const AdoFetch fetch = RecordedFetch(worldFolder);
	const MergeView byBranch = LoadMergeView(WorldTarget(), "story/2104-shortest-path", 0, fetch);
	EXPECT_TRUE(byBranch.error.empty()) << byBranch.error;
	EXPECT_EQ(byBranch.pullRequest.id, 2104);
	const MergeView byId = LoadMergeView(WorldTarget(), {}, 2102, fetch);
	EXPECT_TRUE(byId.error.empty()) << byId.error;
	EXPECT_EQ(byId.pullRequest.sourceBranch, "story/2102-valve-cmd");
	EXPECT_EQ(byId.workItems.size(), 1u);
}
